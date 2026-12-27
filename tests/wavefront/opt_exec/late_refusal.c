// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions that the optimizing path refuses in its last step (#5829): the thread-local object that .tdata has no room for comes
// after a string, constants of each kind, a table with addresses, helpers and calls, which have a place in the object by then.
// All of that must be taken back. wf_gates compares each object with one where the function was never optimized (--bisect-fn),
// and runs both. REFUSED_LAST puts them after the functions that are optimized instead of before.
//
// Both the functions given back to -O0 and those optimized have static label addresses (#6065).
// They call always_inline functions, which -O0's code expands or, with a loop, calls (#6080).
//
// .tdata holds 256 KiB (WfEngine.tdata_cap). The path keeps the last 64 bytes free and -O0's lowering doesn't, so the first
// function's object, which ends in them, and the second's, which comes after it, fit for -O0 alone.

int printf(const char*, ...);
int puts(const char*);
double sqrt(double);

struct Row { const char* name; double weight; const struct Row* next; long pad[12]; };

#define FIRST_SIZE ((256 << 10) - 48)
#define SECOND_SIZE 4

int shared[4] = { 1, 2, 3, 4 };

#define AI static inline __attribute__((always_inline))
AI int scaled(int x);
AI int summed(int n);

#define EXPANDED                                                                                                             \
    AI int scaled(int x) { return x * 3 - 2; }                                                                               \
    AI int summed(int n) { int r = 0; for (int i = 0; i < n; i += 1) { r += scaled(i); } return r; }

#define REFUSED(f, text, number, size)                                                                                       \
    int f(int k)                                                                                                             \
    {                                                                                                                        \
        static void* volatile both[2] = { &&use, &&use };                                                                    \
        goto *both[k & 1];                                                                                                   \
    use:;                                                                                                                    \
        static const struct Row rows[2] = { { text " one", number, &rows[1], { 7 } }, { text " two", -number, 0, { 8 } } }; \
        static int calls;                                                                                                    \
        static _Thread_local signed char counter[size] = { 1 };                                                              \
        static const char* names[3] = { text, "shared text", 0 };                                                            \
        struct Row copy = rows[k & 1];                                                                                       \
        __int128 wide = ((__int128)k << 70) / (k + 3);                                                                       \
        calls += 1;                                                                                                          \
        printf("%s %s %.2f %.3f %d\n", copy.name, names[k & 1], copy.weight * number, sqrt(number + k), (int)(wide >> 64)); \
        counter[k & 3] += shared[k & 3] + scaled(calls) + summed(k & 3) + (int)copy.pad[0];                                  \
        return counter[0] * 10 + counter[k & 3];                                                                             \
    }

#define OPTIMIZED                                                                                                            \
    int plain(int k)                                                                                                         \
    {                                                                                                                        \
        static void* const target[] = { &&first, &&other };                                                                  \
        goto *target[k & 1];                                                                                                 \
    other:                                                                                                                   \
        k += 2;                                                                                                              \
    first:;                                                                                                                  \
        static const char* names[3] = { "plain", "shared text", 0 };                                                         \
        struct Row row = { names[k & 1], 2.5, 0, { k } };                                                                    \
        struct Row copy = row;                                                                                               \
        __int128 wide = ((__int128)k << 70) / (k + 3);                                                                       \
        printf("%s %.2f %.3f %d\n", copy.name, copy.weight * 1.25, sqrt(k + 2.0), (int)(wide >> 64));                        \
        return (int)copy.pad[0] + shared[k & 3];                                                                             \
    }                                                                                                                        \
    int after(int k)                                                                                                         \
    {                                                                                                                        \
        puts("shared text");                                                                                                 \
        return plain(k) * 2;                                                                                                 \
    }

#define MAIN                                                                                                                 \
    int main(void)                                                                                                           \
    {                                                                                                                        \
        int sum = 0;                                                                                                         \
        for (int k = 0; k < 4; k += 1)                                                                                       \
        {                                                                                                                    \
            sum += refused_a(k) + refused_b(k) + plain(k) + after(k);                                                        \
        }                                                                                                                    \
        printf("%d\n", sum);                                                                                                 \
        return 0;                                                                                                            \
    }

int refused_a(int);
int refused_b(int);

// The refused functions are the first two, or the last two of seven: --bisect-fn takes the indexes of the others.
#ifdef REFUSED_LAST
EXPANDED
OPTIMIZED
MAIN
REFUSED(refused_a, "first", 1.25, FIRST_SIZE)
REFUSED(refused_b, "second", 7.75, SECOND_SIZE)
#else
REFUSED(refused_a, "first", 1.25, FIRST_SIZE)
REFUSED(refused_b, "second", 7.75, SECOND_SIZE)
OPTIMIZED
MAIN
EXPANDED
#endif
