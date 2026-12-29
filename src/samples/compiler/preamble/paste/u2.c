#include "paste.h"
_Static_assert(FIELD(int) == value_1 && FIELD(char) == 3, "a pasted name is replaced before JOIN gets it");
_Static_assert(PAIR(int, char) == 10 + 3 && PAIRS(char, int) == 3 * 10 + 1, "and in each argument");
int start_2(void) { return START(1) + STARTS(1); }
int hand_2 = HAND(3);
_Static_assert(HAND(3) == 6, "one argument");
_Static_assert(LONG(p, q) == value_1 && LONG(p, r) == 6 && LONG(, ) == 7 && NOTHING(, ) == 5, "a long chain, and an empty one");
_Static_assert(HAND(SPLIT) == 10 && FIXED() == 11, "the arguments that SPLIT divides");
_Static_assert(HAND(3) == 6 && FIELD(int) == value_1, "the same plans behind SPLIT");
_Static_assert(DROP_SHOW(DROP_LIST) == 2 && DROP_SHOW(DROP_SAFE(2)) == 6, "dropped argument with unmatched parens across batch plans");
_Static_assert(DROP_USE(__COUNTER__) == 1 && DROP_FWD(__COUNTER__, 9) == 9 && DROP_SINK(__COUNTER__, 9) == 9 && __COUNTER__ == 2, "dropped __COUNTER__ prescan across batch plans");
