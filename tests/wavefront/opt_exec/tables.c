// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fills each of the tables that the optimizer has for a unit (#6396): symbols, names, data, relocations and parameters, and the places of its
// symbols. In wf_gates' san gate they start with one element each, and one is refused more room at each place in turn. What a function
// brings is told from what every other one does: its strings, its table of addresses, its static object and its arguments.
int printf(const char* format, ...);
unsigned long strlen(const char* s);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, unsigned long n);
int memcmp(const void* a, const void* b, unsigned long n);
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
char* strstr(const char* s, const char* t);
unsigned long strspn(const char* s, const char* t);
unsigned long strcspn(const char* s, const char* t);
int atoi(const char* s);
long atol(const char* s);
int abs(int x);
long labs(long x);
int toupper(int c);
int tolower(int c);
int isalpha(int c);
int isdigit(int c);
int isspace(int c);
int isupper(int c);
int islower(int c);
int isalnum(int c);
int isxdigit(int c);
int ispunct(int c);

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

// Names more functions from outside than the unit has symbols before, so that the symbols grow for one of these.
static __attribute__((noinline)) unsigned outside(unsigned h, const char* s, const char* t)
{
    h = h * 3u + (strcmp(s, t) < 0) + (strncmp(s, t, 3u) < 0) * 2 + (memcmp(s, t, 2u) == 0) * 4;
    h = h * 5u + (strchr(s, 'e') != 0) + (strrchr(s, 'x') != 0) * 2 + (strstr(s, t) != 0) * 4;
    h = h * 7u + (unsigned)strspn(s, t) + (unsigned)strcspn(s, t) + (unsigned)atoi(t) + (unsigned)atol(t) + (unsigned)abs(-(int)(h & 7u)) + (unsigned)labs(-5L);
    h = h * 11u + (unsigned)toupper(s[0]) + (unsigned)tolower(s[1]) + (isalpha(s[0]) != 0) + (isdigit(t[0]) != 0) * 2 + (isspace(s[2]) != 0) * 4;
    h = h * 13u + (isupper(s[0]) != 0) + (islower(s[0]) != 0) * 2 + (isalnum(s[1]) != 0) * 4 + (isxdigit(s[1]) != 0) * 8 + (ispunct(s[2]) != 0) * 16;
    return h;
}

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
    h = outside(h, "every one of them", "17 more");
    h = function_number_3(h, 2, 5L, (Pair){ 3, 4 }, (Big){ { 1 } });
    printf("%u %d %d %d %d %d\n", h, counter, common_values[0], common_values[1], common_values[2], common_values[3]);
    return 0;
}
