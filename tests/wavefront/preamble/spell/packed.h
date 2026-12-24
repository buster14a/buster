// #pragma pack keeps the header recorder from replaying this header, so the captured preamble holds the bodies and the plans
// that its own declarations made, and a restore has to bring their spellings back (#6326).
#ifndef PACKED_H
#define PACKED_H
#define SPELL1(x) #x
#define SPELL(x) SPELL1(x)
#define JOIN1(a, b) a##b
#define JOIN(a, b) JOIN1(a, b)
#pragma pack(push, 1)
#define BIG 10000000000
#define HEX 0xffffffffffLL
#define UNS 4294967295u
#define CHR u'a'
#define FLT 1.50F
#define SAME 0x2540be400 10000000000L BIG
#define SUM ( BIG + HEX )
#define TEXT SPELL(version 1.2)
#define LIMIT JOIN(BIG, UL)
struct packed { char c; long l; };
#pragma pack(pop)
extern char packed_name[sizeof SPELL(BIG) + sizeof SPELL(SUM) + sizeof SPELL(SAME) + sizeof SPELL(HEX UNS CHR FLT) + sizeof TEXT];
extern char packed_limit[LIMIT > HEX ? 1 : 2];
#endif
