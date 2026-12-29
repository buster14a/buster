// Plans with a paste in a call's argument (#6207), which later units take from the batch's templates: the paste's marks and the names
// that are hidden around it have to come along. The units assert the values, which are clang's.
#ifndef PASTE_H
#define PASTE_H
#define JOIN1(a, b) a##b
#define JOIN(a, b) JOIN1(a, b)
#define NAME_int value
#define FIELD(x) JOIN(NAME_##x, _1)
#define PAIR(a, b) (JOIN(NAME_##a, _1) * 10 + JOIN(NAME_##b, _1))
#define PAIRS(...) PAIR(__VA_ARGS__)
enum { value_1 = 1, NAME_int_1 = 2, NAME_char_1 = 3, other_1 = 4 };
// The pasted name's macro uses the name of the macro that it was handed through.
static inline int LOOP_1(int a) { return a + 40; }
#define OBJECT_1 LOOP_1(1) + 1
#define LOOP_1(a) OBJECT_##a
#define START(x) LOOP_1(x)
#define STARTS(...) START(__VA_ARGS__)
// 31 operands and JOIN's _1 are the 32 that a plan's `##` can have, and all of them may be empty (the sanitizer gates run these units).
#define LONG(x, y) JOIN(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x, _1)
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpqp value
#define KEEP(x) x
#define NOTHING(x, y) (5 KEEP(x##y))
enum { prprprprprprprprprprprprprprprp_1 = 6, _1 = 7 };
// Macros whose own parentheses don't match, which some units use and others don't.
#define TWICE(p) (p * 2)
#define HAND(p) TWICE(p)
#define SPLIT 3) + (4
#define FIXED() TWICE(SPLIT)
// Dropped arguments whose cached plans are shared across batch units (#6634).
#define DROP_INNER(a) 5 -
#define DROP_SHOW(x) (DROP_INNER(x) - 1)
#define DROP_LIST 1)(2
#define DROP_ONE(p) 1
#define DROP_USE(x) DROP_ONE(x)
#define DROP_SINK(a, b) b
#define DROP_FWD(a, b) DROP_SINK(a, b)
#define DROP_SAFE(x) ((x) + 1)
#endif
