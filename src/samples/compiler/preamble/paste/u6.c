#include "paste.h"
#undef NAME_int
_Static_assert(FIELD(int) == NAME_int_1 && PAIR(int, int) == 22, "no macro any more");
#define NAME_int value
_Static_assert(FIELD(int) == value_1 && FIELD(char) == 3, "a pasted name is replaced before JOIN gets it");
_Static_assert(PAIR(int, char) == 10 + 3 && PAIRS(char, int) == 3 * 10 + 1, "and in each argument");
int start_6(void) { return START(1) + STARTS(1); }
int hand_6 = HAND(3);
_Static_assert(HAND(3) == 6, "one argument");
_Static_assert(LONG(p, q) == value_1 && LONG(p, r) == 6 && LONG(, ) == 7 && NOTHING(, ) == 5, "a long chain, and an empty one");
_Static_assert(HAND(SPLIT) == 10 && FIXED() == 11, "the arguments that SPLIT divides");
