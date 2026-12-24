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
#define JOINED JOIN(77777777777, LL)
#define TEXT SPELL(version 1.2)
#define TEXTS SPELL(SUM) SPELL(SCALE(3)) SPELL(LIST(3)) SPELL(JOIN(BIG, UL))
#define LIMIT JOIN(BIG, UL)
#define TAG(a, b) spell_tag(SPELL(kept by one variadic plan), a, b)
#define TAGGED(...) TAG(__VA_ARGS__)
double spell_sum(double a, ...);
long spell_tag(const char *text, int a, long b);
#endif
