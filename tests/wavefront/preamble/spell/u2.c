#include "spell.h"
const char *const own_2 = SPELL(own text which is longer than all that the macros of the preamble made) SPELL(own_2 32000000000 u'2');
double use_2(void) { return spell_sum(SUM, SCALE(2), LIMIT, spell_sum LIST(1, 2)); }
const char name_2[] = "spelled:" TEXT "|" SPELL(BIG HEX UNS CHR NEG FLT) "|" SPELL(CUT) "|" SPELL(CLI) "|" SPELL(SUM)
                       "|" SPELL(SCALE(2)) "|" SPELL_VA(LIST(1, 2)) "|" SPELL(LIMIT) "|" SPELL(JOIN(CLI, l)) "|" TEXTS
                       "|" TEXTS2 "|" SPELL(PLAIN()) SPELL_VA(VARIED(, )) SPELL(PLAIN(SAME)) "|";
long same_2[] = {PLAIN_SUM(1), PLAIN_SUM(), VARIED_SUM(1, 2), VARIED_SUM(, 2)};
long long joined_2 = JOINED + CLI;
long tag_2(void) { return TAGGED(2, BIG); }
