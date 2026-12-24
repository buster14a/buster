// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __atomic_compare_exchange_n at every width writes `*expected` only when it fails (#6259). After a success that memory may be
// another thread's, and a late store to it loses what that thread wrote, but threads show that only by luck. So `expected` is
// also the object itself here: the exchange then always succeeds, and a store after it undoes it. The optimizer's code ends a
// block at the exchange, so the operands, arguments and variables that wait for its value are read behind that, and a step of
// one of them (`a++`) in front of the exchange must not change what was read.
typedef unsigned char U8;
typedef unsigned short U16;
typedef unsigned U32;
typedef unsigned long U64;
typedef unsigned __int128 U128;

void ce_report(const char* what, U64 value, U64 low, U64 high);

#define FN __attribute__((noinline, target("cx16")))
#define EXCHANGE(at, expected, desired) __atomic_compare_exchange_n(at, expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
#define TRY(at, expected, desired) __atomic_compare_exchange_n(at, expected, desired, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)

FN U64 ce_mix(U64 a, U64 b, U64 c, U64 d, U64 e)
{
    return a + b * 3 + c * 7 + d * 11 + e * 13;
}

#define WIDTH(T)                                                                                                \
    FN _Bool ce_itself_##T(T* at, T desired)                                                                    \
    {                                                                                                           \
        return EXCHANGE(at, at, desired);                                                                       \
    }                                                                                                           \
    FN _Bool ce_exchange_##T(T* at, T* expected, T desired)                                                     \
    {                                                                                                           \
        return EXCHANGE(at, expected, desired);                                                                 \
    }                                                                                                           \
    FN void ce_unused_##T(T* at, T* expected, T desired)                                                        \
    {                                                                                                           \
        EXCHANGE(at, expected, desired);                                                                        \
    }                                                                                                           \
    FN T ce_local_##T(T* at, T expected, T desired)                                                             \
    {                                                                                                           \
        const _Bool done = EXCHANGE(at, &expected, desired);                                                    \
        return done ? (T)(expected + 100) : expected;                                                           \
    }                                                                                                           \
    FN U64 ce_operands_##T(T* at, T* expected, T desired, U64 x, U64 y)                                         \
    {                                                                                                           \
        U64 a = x + 1;                                                                                          \
        U64 b = y ^ 3;                                                                                          \
        a = a * (b + EXCHANGE(at, expected, desired) * 7u + y) + a - b;                                         \
        b = a + b * EXCHANGE(at, expected, (T)(desired + b)) + b;                                               \
        a = b * 5 + ({ U64 z = a + 1; z = z * EXCHANGE(at, expected, desired) + z; z + a; }) + a;               \
        return a ^ b;                                                                                           \
    }                                                                                                           \
    FN U64 ce_arguments_##T(T* at, T* expected, T desired, U64 x)                                               \
    {                                                                                                           \
        U64 a = x + 2;                                                                                          \
        a = ce_mix(a, a + 2, EXCHANGE(at, expected, desired), a, a * 3);                                        \
        return a + ce_mix(a, x, a ^ x, EXCHANGE(at, expected, (T)(desired + 1)), a) * a;                        \
    }                                                                                                           \
    FN U64 ce_nested_##T(T* at, T* other, T* expected, T desired, U64 x)                                        \
    {                                                                                                           \
        U64 a = x + 3;                                                                                          \
        a = a + EXCHANGE(at, expected, (T)(desired + EXCHANGE(other, other, desired) * 2 + a)) * 10u + a * 100; \
        return a * 3;                                                                                           \
    }                                                                                                           \
    FN U64 ce_conditions_##T(T* at, T* expected, T desired, U64 x)                                              \
    {                                                                                                           \
        U64 a = x;                                                                                              \
        a = (x & 1) != 0 && EXCHANGE(at, expected, desired)           ? a + 5                                   \
            : EXCHANGE(at, expected, (T)(desired + 1)) || (a += 9) > 9 ? a * 2 + EXCHANGE(at, at, desired)      \
                                                                       : a * 3;                                 \
        if (!EXCHANGE(at, expected, (T)(desired + a)))                                                          \
        {                                                                                                       \
            a += (U64)*expected;                                                                                \
        }                                                                                                       \
        return a;                                                                                               \
    }                                                                                                           \
    FN U64 ce_tries_##T(T* at, T by, int count)                                                                 \
    {                                                                                                           \
        U64 tries = 0;                                                                                          \
        for (int i = 0; i < count; i += 1)                                                                      \
        {                                                                                                       \
            T old = (T)(i * 3);                                                                                 \
            while (!TRY(at, &old, (T)(old + by)))                                                               \
            {                                                                                                   \
                tries += 1;                                                                                     \
            }                                                                                                   \
        }                                                                                                       \
        return tries;                                                                                           \
    }                                                                                                           \
    FN U64 ce_steps_##T(T* at, T* expected, T desired, U64 a, int count)                                        \
    {                                                                                                           \
        U64 b = a * 5;                                                                                          \
        U64 sum = 0;                                                                                            \
        for (int i = 0; i < count; i += 1)                                                                      \
        {                                                                                                       \
            sum += a++ * 3 + EXCHANGE(at, expected++, desired) * 5u;                                            \
            sum = sum * 7 + ce_mix(a++, sum, b++ + EXCHANGE(at, expected++, (T)(desired + 1)), (U64)i, 2);      \
        }                                                                                                       \
        return sum;                                                                                             \
    }                                                                                                           \
    static void run_##T(void)                                                                                   \
    {                                                                                                           \
        const T start = (T)((T)0x1234567890ABCDEF << (sizeof(T) * 4 - 1)) | 0x55;                               \
        const T top = (T)((T)1 << (sizeof(T) * 8 - 1));                                                         \
        for (U64 i = 0; i < 6; i += 1)                                                                          \
        {                                                                                                       \
            const U64 x = i >> 1;                                                                               \
            const T first = (i & 1) != 0 ? start : (T)(start ^ top);                                            \
            T at = start;                                                                                       \
            T other = (T)(start + 9);                                                                           \
            T expected = first;                                                                                 \
            REPORT(T, "itself", ce_itself_##T(&at, (T)(x + 7)), at);                                            \
            at = start;                                                                                         \
            REPORT(T, "exchange", ce_exchange_##T(&at, &expected, (T)(x + 7)), at);                             \
            REPORT(T, "expected", 0, expected);                                                                 \
            at = start;                                                                                         \
            expected = first;                                                                                   \
            ce_unused_##T(&at, &expected, (T)(x + 8));                                                          \
            REPORT(T, "unused", 0, at + expected * 3);                                                          \
            at = start;                                                                                         \
            const T was = ce_local_##T(&at, first, 9);                                                          \
            REPORT(T, "local", 0, at + was * 3);                                                                \
            at = start;                                                                                         \
            expected = first;                                                                                   \
            REPORT(T, "operands", ce_operands_##T(&at, &expected, 5, x, x + 7), at + expected * 3);             \
            at = start;                                                                                         \
            expected = first;                                                                                   \
            REPORT(T, "arguments", ce_arguments_##T(&at, &expected, 6, x), at + expected * 3);                  \
            at = start;                                                                                         \
            expected = first;                                                                                   \
            REPORT(T, "nested", ce_nested_##T(&at, &other, &expected, 4, x), at + expected * 3 + other * 5);    \
            at = start;                                                                                         \
            expected = first;                                                                                   \
            REPORT(T, "conditions", ce_conditions_##T(&at, &expected, 17, x), at + expected * 3);               \
            REPORT(T, "tries", ce_tries_##T(&at, (T)(x + 1), 50), at);                                          \
            T row[6] = { first, 3, 3, 4, 4, 9 };                                                                \
            at = start;                                                                                         \
            const U64 sum = ce_steps_##T(&at, row, 3, x, 3);                                                    \
            for (int k = 0; k < 6; k += 1)                                                                      \
            {                                                                                                   \
                at = (T)(at * 3 + row[k]);                                                                      \
            }                                                                                                   \
            REPORT(T, "steps", sum, at);                                                                        \
        }                                                                                                       \
    }

#define REPORT(T, what, value, bits)                                        \
    do                                                                      \
    {                                                                       \
        const U64 result = (value);                                         \
        const T left = (T)(bits);                                           \
        ce_report(#T " " what, result, (U64)left, (U64)((U128)left >> 64)); \
    } while (0)

WIDTH(U8)
WIDTH(U16)
WIDTH(U32)
WIDTH(U64)
WIDTH(U128)

// A pointer, whose `expected` is computed, and the exchange in functions whose bodies the caller takes.
FN _Bool ce_pointer(int** slots, int i, int* desired)
{
    return EXCHANGE(&slots[i], &slots[i + (i & 1)], desired);
}

static inline _Bool take(U32* at, U32* expected, U32 desired)
{
    return EXCHANGE(at, expected, desired);
}

FN U64 ce_inlined(U32* at, U32* expected, U32 desired, U64 x)
{
    U64 a = x + 2;
    a = a * take(at, expected, desired) + (a - 1) * 10;
    return a + take(at, at, desired * 2) * a;
}

// More blocks than the optimizer first gives a function of this size.
#define ADD EXCHANGE(at, at, *at + 1),
#define ADD10 ADD ADD ADD ADD ADD ADD ADD ADD ADD ADD
#define ADD100 ADD10 ADD10 ADD10 ADD10 ADD10 ADD10 ADD10 ADD10 ADD10 ADD10
FN U32 ce_many(U32* at)
{
    return ADD100 ADD100 ADD100 *at;
}

void ce_run(void)
{
    run_U8();
    run_U16();
    run_U32();
    run_U64();
    run_U128();
    int objects[4] = { 0, 1, 2, 3 };
    for (int i = 0; i < 2; i += 1)
    {
        int* slots[3] = { &objects[0], &objects[1], &objects[2] };
        const _Bool done = ce_pointer(slots, i, &objects[3]);
        ce_report("pointer", done, (U64)(slots[i] - objects), (U64)(slots[2] - objects));
        U32 at = 5;
        U32 expected = 5 + (U32)i;
        const U64 value = ce_inlined(&at, &expected, 40, 3);
        ce_report("inlined", value, at, expected);
    }
    U32 count = 7;
    ce_report("many", ce_many(&count), count, 0);
}
