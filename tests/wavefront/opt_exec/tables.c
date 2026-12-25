// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fills each of the tables that the optimizer has for a unit (#6396): symbols, names, data, relocations and parameters, and the places of its
// symbols. In wf_gates' san gate they start with one element each, and one is refused more room at each place in turn. What a function
// brings is told from what every other one does: its strings, its table of addresses, its static object and its arguments.
int printf(const char* format, ...);
unsigned long strlen(const char* s);

typedef struct Pair Pair;
struct Pair
{
    long first;
    long second;
};

typedef struct Big Big;
struct Big
{
    int lanes[9];
};

static const char* const shared[3] = { "shared zero", "shared one", "shared two" };
static int counter = 17;
int common_values[4];

static unsigned mix(unsigned h, const char* s)
{
    for (unsigned long i = 0u; i < strlen(s); i += 1u)
    {
        h = h * 31u + (unsigned char)s[i];
    }
    return h;
}

static inline __attribute__((always_inline)) int taken(int x, int y)
{
    return x * 3 - y;
}

static __attribute__((noinline)) long pair_sum(Pair p, Big b, int i)
{
    return p.first * 2 + p.second + b.lanes[i];
}

#define FUNCTION(N, A, B)                                                                                    \
    static __attribute__((noinline)) unsigned function_number_##N(unsigned h, int x, long y, Pair p, Big b) \
    {                                                                                                        \
        static int calls_of_this_one = N * 5 + 1;                                                            \
        static const char* const own[4] = { "first of " #N, "second of " #N, A, B };                         \
        static const int* const places[2] = { &counter, &common_values[N & 3] };                             \
        calls_of_this_one += taken(x, (int)y);                                                               \
        common_values[N & 3] += calls_of_this_one;                                                           \
        h = mix(h, own[x & 3]);                                                                              \
        h = mix(h, shared[N % 3]);                                                                           \
        h = h * 33u + (unsigned)(*places[x & 1]);                                                            \
        b.lanes[N % 9] += N;                                                                                 \
        return h * 7u + (unsigned)pair_sum(p, b, N % 9) + (unsigned)calls_of_this_one;                       \
    }

FUNCTION(1, "ein Text", "noch einer")
FUNCTION(2, "a longer text with more in it than the others have", "x")
FUNCTION(3, "", "drei")
FUNCTION(4, "vier", "four, which is even")
FUNCTION(5, "cinq", "cinco")
FUNCTION(6, "sechs", "six")
FUNCTION(7, "sept et encore quelques mots", "seven")
FUNCTION(8, "acht", "eight")

typedef unsigned Function(unsigned h, int x, long y, Pair p, Big b);

static Function* const all[8] = {
    function_number_1, function_number_2, function_number_3, function_number_4, function_number_5, function_number_6, function_number_7, function_number_8,
};

int main(void)
{
    unsigned h = 1u;
    for (int i = 0; i < 40; i += 1)
    {
        const Pair p = { i * 11, 1000 - i };
        const Big b = { { i, i + 1, i + 2, i + 3, i + 4, i + 5, i + 6, i + 7, i + 8 } };
        h = all[i % 8](h, i, i * 2L, p, b);
        counter += (int)(h & 15u);
        printf("%d: %u\n", i, h);
    }
    h = function_number_3(h, 2, 5L, (Pair){ 3, 4 }, (Big){ { 1 } });
    printf("%u %d %d %d %d %d\n", h, counter, common_values[0], common_values[1], common_values[2], common_values[3]);
    return 0;
}
