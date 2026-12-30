// The name that the paste makes is a macro here, which ends the plans of the units before.
#include "paste.h"
#define NAME_char other
_Static_assert(FIELD(int) == value_1 && FIELD(char) == 4, "a pasted name is replaced before JOIN gets it");
_Static_assert(PAIR(int, char) == 10 + 4 && PAIRS(char, int) == 4 * 10 + 1, "and in each argument");
int start_4(void) { return START(1) + STARTS(1); }
int hand_4 = HAND(3);
_Static_assert(HAND(3) == 6, "one argument");
_Static_assert(LONG(p, q) == value_1 && LONG(p, r) == 6 && LONG(, ) == 7 && NOTHING(, ) == 5, "a long chain, and an empty one");
#undef NAME_char
_Static_assert(FIELD(char) == 3, "and no macro again");
