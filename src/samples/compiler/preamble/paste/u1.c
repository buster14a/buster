// No macro here has parentheses that do not match, and later units take the plans of this one.
#include "paste.h"
_Static_assert(FIELD(int) == value_1 && FIELD(char) == 3, "a pasted name is replaced before JOIN gets it");
_Static_assert(PAIR(int, char) == 10 + 3 && PAIRS(char, int) == 3 * 10 + 1, "and in each argument");
int start_1(void) { return START(1) + STARTS(1); }
int hand_1 = HAND(3);
_Static_assert(HAND(3) == 6, "one argument");
_Static_assert(LONG(p, q) == value_1 && LONG(p, r) == 6 && LONG(, ) == 7 && NOTHING(, ) == 5, "a long chain, and an empty one");
_Static_assert(DROP_SHOW(3) == 6 && DROP_SHOW(DROP_SAFE(2)) == 6 && DROP_FWD(DROP_SAFE(1), 9) == 9, "harmless dropped arguments stay planned");
_Static_assert(DROP_SINK(__COUNTER__, 9) == 9 && __COUNTER__ == 0, "direct discard does not advance __COUNTER__");
