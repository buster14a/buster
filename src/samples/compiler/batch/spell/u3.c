#include "spell.h"
const char *const own_3 = SPELL(bb) SPELL(own_3 33000000000 u'3');
double use_3(void) { return spell_sum(SUM, SCALE(2), LIMIT, spell_sum LIST(1, 2)); }
const char name_3[] = "spelled:" TEXT "|" SPELL(BIG HEX UNS CHR NEG FLT) "|" SPELL(CUT) "|" SPELL(CLI) "|" SPELL(SUM)
                       "|" SPELL(SCALE(2)) "|" SPELL_VA(LIST(1, 2)) "|" SPELL(LIMIT) "|" SPELL(JOIN(CLI, l)) "|" TEXTS
                       "|" TEXTS2 "|" SPELL(PLAIN()) SPELL_VA(VARIED(, )) SPELL(PLAIN(SAME)) "|";
long same_3[] = {PLAIN_SUM(1), PLAIN_SUM(), VARIED_SUM(1, 2), VARIED_SUM(, 2)};
long long joined_3 = JOINED + CLI;
long tag_3(void) { return TAGGED(3, BIG); }
