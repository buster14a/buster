#define WRAPPED [[__clang__::unused]]
#define ALIAS __clang__

[[gnu::unused]] extern int before;

#ifndef VALID_ONLY
WRAPPED int discarded;
int *missing = &discarded;
[[ALIAS::unused]] int discarded_alias = ignored_operand;
WRAPPED int discarded_again, discarded_sibling;
#endif

[[unfamiliar, __clang__]] int later;
[[__clang__::unused]] extern int after;
int *earlier = &before;
int *valid = &after;
