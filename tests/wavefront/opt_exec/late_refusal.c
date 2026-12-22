// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions that the optimizing path refuses in its last step (#5829): the thread-local object comes after a string, constants
// of each kind, a table with addresses, helpers and calls, which have a place in the object by then. All of that must be taken
// back. wf_gates compares each object with one where the function was never optimized (--bisect-fn), and runs both.
// REFUSED_LAST puts them after the functions that are optimized instead of before.

int printf(const char*, ...);
int puts(const char*);
double sqrt(double);

struct Row { const char* name; double weight; const struct Row* next; long pad[12]; };

_Thread_local int counter;
int shared[4] = { 1, 2, 3, 4 };

#define REFUSED(f, text, number)                                                                                             \
    int f(int k)                                                                                                             \
    {                                                                                                                        \
        static const struct Row rows[2] = { { text " one", number, &rows[1], { 7 } }, { text " two", -number, 0, { 8 } } }; \
        static int calls;                                                                                                    \
        static const char* names[3] = { text, "shared text", 0 };                                                            \
        struct Row copy = rows[k & 1];                                                                                       \
        __int128 wide = ((__int128)k << 70) / (k + 3);                                                                       \
        calls += 1;                                                                                                          \
        printf("%s %s %.2f %.3f %d\n", copy.name, names[k & 1], copy.weight * number, sqrt(number + k), (int)(wide >> 64)); \
        counter += shared[k & 3] + calls + (int)copy.pad[0];                                                                 \
        return counter;                                                                                                      \
    }

#define OPTIMIZED                                                                                                            \
    int plain(int k)                                                                                                         \
    {                                                                                                                        \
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

// The refused functions are the first two, or the last two of five: --bisect-fn takes the indexes of the others.
#ifdef REFUSED_LAST
OPTIMIZED
MAIN
REFUSED(refused_a, "first", 1.25)
REFUSED(refused_b, "second", 7.75)
#else
REFUSED(refused_a, "first", 1.25)
REFUSED(refused_b, "second", 7.75)
OPTIMIZED
MAIN
#endif
