// What `#` and `##` make of a preamble's constants (#6326). Each unit first uses the macros in code, which caches their
// plans, and then spells them.
#ifndef SPELL_H
#define SPELL_H
#define SPELL1(x) #x
#define SPELL(x) SPELL1(x)
#define SPELL_VA1(...) #__VA_ARGS__
#define SPELL_VA(...) SPELL_VA1(__VA_ARGS__)
#define JOIN1(a, b) a##b
#define JOIN(a, b) JOIN1(a, b)
#define BIG 10000000000
#define HEX 0xffffffffffLL
#define UNS 4294967295u
#define CHR u'a'
#define NEG '\377'
#define FLT 1.50F
#define CUT 1000\
0000000
#define SUM ( BIG + HEX )
#define SCALE(x) (x * HEX + 0x1p3 + BIG)
#define LIST(...) (__VA_ARGS__, BIG, FLT, CHR)
// One value in five spellings, a parameter with nothing in it, and plans that later units take from the batch's templates:
// PLAIN's is made once, VARIED's once for each number of arguments. TEXTS2 spells them while its own plan is made.
#define SAME 0x2540be400 0x2540BE400 10000000000L 0112402762000 BIG
#define PLAIN(x) [x BIG 0x2540BE400;x]
#define ITEMS(a, b) {a 10000000000L, b 0x2540be400 1.500F}
#define VARIED(...) ITEMS(__VA_ARGS__)
#define TEXTS2 SPELL(SAME) SPELL(PLAIN()) SPELL(PLAIN(HEX)) SPELL_VA(VARIED(1, BIG)) SPELL_VA(VARIED(, 2))
#define PLAIN_SUM(x) (x + BIG - 0x2540BE400)
#define VARIED_SUM2(a, b) (a + 10000000000L - b - 0x2540be400)
#define VARIED_SUM(...) VARIED_SUM2(__VA_ARGS__)
#define JOINED JOIN(77777777777, LL)
#define TEXT SPELL(version 1.2)
#define TEXTS SPELL(SUM) SPELL(SCALE(3)) SPELL(LIST(3)) SPELL(JOIN(BIG, UL))
#define LIMIT JOIN(BIG, UL)
#define TAG(a, b) spell_tag(SPELL(kept by one variadic plan), a, b)
#define TAGGED(...) TAG(__VA_ARGS__)
double spell_sum(double a, ...);
long spell_tag(const char *text, int a, long b);
#endif
