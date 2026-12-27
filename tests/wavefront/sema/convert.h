// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What a unit of wf_sema's matrices `convert` and `into` shares with convert.c, the rest of its program: the types, the
// objects with the operands and the functions that take a value. clang compiles convert.c, so a unit knows no value, and a
// fault that both sides of a call would share shows.
//
// A unit is a form of expression (a row) in a place. It has a function for each source and each destination, from
//   E(s)          the row's expression for the source s, and BEFORE(s) what has to stand in front of it, if anything
//   SOURCES       what s stands for: TYPES, FIELDS or another such list
//   F(s, d)       the place: defines the function s_d, which converts E(s) to d and gives the bytes to O
//   DESTINATIONS  what d stands for: EACH, EACH_INTEGER or another such list
//   VALUES        the operands' values, and UNIT(rule) which of them C defines s_d for (convert.c)

#define TYPES(X) X(b) X(c) X(sc) X(uc) X(s) X(us) X(i) X(u) X(l) X(ul) X(x) X(ux) X(f) X(d) X(ld)
#define INTEGERS(X) X(b) X(c) X(sc) X(uc) X(s) X(us) X(i) X(u) X(l) X(ul) X(x) X(ux)
#define UP_TO_64_BITS(X) X(b) X(c) X(sc) X(uc) X(s) X(us) X(i) X(u) X(l) X(ul) X(f) X(d)
#define FIELDS(X) X(b3u) X(b5s) X(b1b) X(b8uc) X(b40ul) X(b33l) X(b32u)

#define EACH(F, from) F(from, b) F(from, c) F(from, sc) F(from, uc) F(from, s) F(from, us) F(from, i) F(from, u) F(from, l) F(from, ul) F(from, x) F(from, ux) F(from, f) F(from, d) F(from, ld)
#define EACH_INTEGER(F, from) F(from, b) F(from, c) F(from, sc) F(from, uc) F(from, s) F(from, us) F(from, i) F(from, u) F(from, l) F(from, ul) F(from, x) F(from, ux)
#define EACH_FIELD(F, from) F(from, b3u) F(from, b5s) F(from, b1b) F(from, b8uc) F(from, b40ul) F(from, b33l) F(from, b32u)
#define EACH_USE(F, from) \
    F(from, wide) F(from, variadic) F(from, old) F(from, size) F(from, if) F(from, not) F(from, and) F(from, or) F(from, select) F(from, while) F(from, comma)
#define EACH_BUILTIN(F, from) \
    F(from, popcount) F(from, popcountl) F(from, popcountll) F(from, clz) F(from, clzll) F(from, ctz) F(from, ctzll) F(from, bswap16) F(from, bswap32) F(from, bswap64)
#define EACH_FLOATING(F, from) F(from, f) F(from, d) F(from, ld)
#define EACH_INTEGER_USE(F, from) \
    F(from, index) F(from, offset) F(from, back) F(from, step) F(from, front) F(from, far) F(from, inner) F(from, length) F(from, switch) F(from, shift) F(from, shiftl)
#define EACH_WHOLE_USE(F, from) F(from, whole) F(from, third) F(from, thirdl) F(from, rest) F(from, restl) F(from, last)

typedef _Bool b_t;
typedef char c_t;
typedef signed char sc_t;
typedef unsigned char uc_t;
typedef short s_t;
typedef unsigned short us_t;
typedef int i_t;
typedef unsigned u_t;
typedef long l_t;
typedef unsigned long ul_t;
typedef __int128 x_t;
typedef unsigned __int128 ux_t;
typedef float f_t;
typedef double d_t;
typedef long double ld_t;
// How many bytes hold the value. A long double has six more.
enum { b_z = 1, c_z = 1, sc_z = 1, uc_z = 1, s_z = 2, us_z = 2, i_z = 4, u_z = 4, l_z = 8, ul_z = 8, x_z = 16, ux_z = 16, f_z = 4, d_z = 8, ld_z = 10 };

typedef unsigned b3u_t;
typedef int b5s_t;
typedef _Bool b1b_t;
typedef unsigned char b8uc_t;
typedef unsigned long b40ul_t;
typedef long b33l_t;
typedef unsigned b32u_t;
enum { b3u_w = 3, b5s_w = 5, b1b_w = 1, b8uc_w = 8, b40ul_w = 40, b33l_w = 33, b32u_w = 32 };
#define FIELD(d) d##_t d : d##_w;
struct Fields
{
    FIELDS(FIELD)
};
extern struct Fields gb, tb;

struct Three
{
    int v[3];
};
extern int one;              // 1
extern signed char* bytes;   // the middle of 601 bytes
extern long* longs;          // and of as many longs
extern struct Three* threes; // and structs
void O(const void* p, unsigned long n);
void third(long double v);

// g is the operand, h a small number, and t an object that an operator changes; ga and ta are _Atomic ones.
#define DECLARE(d)                                                                                                                       \
    extern d##_t g_##d, h_##d, t_##d, *p_##d, *q_##d;                                                                                    \
    extern _Atomic d##_t ga_##d, ta_##d;                                                                                                 \
    d##_t give_##d(void);                                                                                                                \
    void take_##d(d##_t v);                                                                                                              \
    extern void (*by_pointer_##d)(d##_t v);                                                                                              \
    void on_stack_##d(int, int, int, int, int, int, double, double, double, double, double, double, double, double, d##_t v, int after); \
    void returned_##d(d##_t (*f)(void));
TYPES(DECLARE)

// The operands once more, as members.
#define MEMBER(d) d##_t m_##d;
struct Members
{
    char c;
    TYPES(MEMBER)
};
extern struct Members gm;

// h's value as a literal, where C has one of the type.
#define K_b ((b_t)1)
#define K_c ((c_t)3)
#define K_sc ((sc_t)3)
#define K_uc ((uc_t)3)
#define K_s ((s_t)3)
#define K_us ((us_t)3)
#define K_i 3
#define K_u 3u
#define K_l 3l
#define K_ul 3ul
#define K_x ((x_t)3)
#define K_ux ((ux_t)3)
#define K_f 3.0f
#define K_d 3.0
#define K_ld 3.0l

// What an operation gives, at full width, and its type, for an r without side effects. Of an integer r and ~r one is negative. So what an unsigned int and an
// unsigned long make of both tells the six promoted types apart, whatever r is.
#define O_INTEGER(r)                                                                                                          \
    {                                                                                                                         \
        const ux_t v[5] = { (ux_t)(r), (ux_t)(~(r) / 3u), (ux_t)(~(r) / 3ul), (ux_t)((r) / 3u), (ux_t)((r) / 3ul) };        \
        O(v, sizeof(v));                                                                                                       \
    }
// A long double holds every floating r. A third is another number in each floating type, if r is finite, and third() wants one
// finite r of each operation.
#define O_FLOATING(r)                            \
    {                                            \
        const long double v = (r);               \
        O(&v, 10);                               \
        third(((r) * 0 + 1) / 3);                \
    }
// The type that the expression is declared to have.
#define O_TYPE(r)                                                                                                                                                          \
    {                                                                                                                                                                      \
        const char v = _Generic((r), int: 1, unsigned: 2, long: 3, unsigned long: 4, __int128: 5, unsigned __int128: 6, float: 7, double: 8, long double: 9, default: 0); \
        O(&v, 1);                                                                                                                                                          \
    }
#define O_INT(r) _Static_assert(_Generic((r), int: 1, default: 0), "an int");

// One of these by the type that e has after the default promotions.
#define PROMOTED(e, i, u, l, ul, x, ux, d, ld) \
    _Generic((e), default: i, unsigned: u, long: l, unsigned long: ul, __int128: x, unsigned __int128: ux, float: d, double: d, long double: ld)
void take_variadic(int kind, ...);
int old_i(), old_u(), old_l(), old_ul(), old_x(), old_ux(), old_d(), old_ld();

#define USE_wide(e) long double v = e; O(&v, 10);
#define USE_variadic(e) take_variadic(PROMOTED(e, 0, 1, 2, 3, 4, 5, 6, 7), e);
#define USE_old(e) PROMOTED(e, old_i, old_u, old_l, old_ul, old_x, old_ux, old_d, old_ld)(e);
#define USE_size(e) int v = sizeof(+(e)); O(&v, 4);
#define USE_if(e) int v = 1; if (e) { v = 2; } O(&v, 4);
#define USE_not(e) int v = !(e); O(&v, 4);
#define USE_and(e) int v = (e) && one; O(&v, 4);
#define USE_or(e) int v = !one || (e); O(&v, 4);
#define USE_select(e) int v = (e) ? 5 : 6; O(&v, 4);
#define USE_while(e) int v = 1; while (e) { v = 2; break; } O(&v, 4);
#define USE_comma(e) long double v = (one, (e)); O(&v, 10);
#define USE_index(e) signed char v = bytes[e]; O(&v, 1);
#define USE_offset(e) long v = (bytes + (e)) - bytes; O(&v, 8);
#define USE_back(e) long v = (bytes - (e)) - bytes; O(&v, 8);
#define USE_step(e) signed char* p = bytes; p += e; long v = p - bytes; O(&v, 8);
#define USE_front(e) long v = ((e) + longs) - longs; O(&v, 8);
#define USE_far(e) long v = (char*)(longs - (e)) - (char*)longs; O(&v, 8);
#define USE_inner(e) long v = (char*)&threes[e].v[1] - (char*)threes; O(&v, 8);
#define USE_length(e) long v = sizeof(char[e]); O(&v, 8);
#define USE_switch(e) int v = 0; switch (e) { case 1: v = 1; break; case 5: v = 5; break; case -1: v = 7; break; case 255: v = 9; break; default: v = 3; } O(&v, 4);
#define USE_shift(e) int v = 1 << (e); O(&v, 4);
#define USE_shiftl(e) long v = 1L << (e); O(&v, 8);
#define USE_whole(e) ux_t v = e; O(&v, 16);
#define USE_third(e) ux_t v = (e) / 3u; O(&v, 16);
#define USE_thirdl(e) ux_t v = (e) / 3ul; O(&v, 16);
#define USE_rest(e) ux_t v = ~(e) / 3u; O(&v, 16);
#define USE_restl(e) ux_t v = ~(e) / 3ul; O(&v, 16);
#define USE_last(e) ux_t v = (one, (e)); O(&v, 16);

enum { ALL, SUMS, PRODUCTS, DOUBLES, TRUNCATES }; // VALUES
enum { ANY, CONVERTS, ADDS, ADDS_ATOMICALLY, SUBTRACTS, MULTIPLIES, DIVIDES, REMAINDERS, SHIFTS, OPERATES, QUOTIENTS, CALLS_BUILTIN, USES_INTEGER }; // rules

// Tells convert.c what the operand is.
void seen_float(long double v);
void seen_integer(__int128 v);
void seen_unsigned(unsigned __int128 v);

typedef struct Unit Unit;
struct Unit
{
    const char* sources; // each name with a space behind it
    const char* destinations;
    void (*const* see)(void);
    void (*const* functions)(void); // a source's stand together
    int values;
    int rule;
};
extern const Unit unit;

#define FUNCTIONS(s) DESTINATIONS(F, s)
#define SEE(s) \
    static void see_##s(void) { BEFORE(s) _Generic((E(s)), float: seen_float, double: seen_float, long double: seen_float, unsigned __int128: seen_unsigned, default: seen_integer)(E(s)); }
#define SEE_ADDRESS(s) see_##s,
#define ADDRESS(s, d) s##_##d,
#define ADDRESSES(s) DESTINATIONS(ADDRESS, s)
#define NAME(s) #s " "
#define NAME_TO(s, d) #d " "
#define UNIT(rule)                                                   \
    SOURCES(FUNCTIONS)                                               \
    SOURCES(SEE)                                                     \
    static void (*const see[])(void) = { SOURCES(SEE_ADDRESS) };     \
    static void (*const functions[])(void) = { SOURCES(ADDRESSES) }; \
    const Unit unit = { SOURCES(NAME), DESTINATIONS(NAME_TO, ), see, functions, VALUES, rule };
