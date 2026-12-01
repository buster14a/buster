#define MODE(operand) [[gnu::mode(operand)]]
[[gnu::mode(-1       token), gnu::mode(BOGUS)]] int dropped_tail;
[[gnu::mode(-1), gnu::mode(1+(2) "word"), gnu::mode(BOGUS)]] int retained;
[[gnu::mode(QI + 1)]] int identifier_argument;
[[gnu::mode(3+), gnu::mode(BOGUS)]] int dangling;
[[gnu::mode(1   if)]] int keyword;
MODE(-1 stray) int expanded;
[[gnu::unknown(-1 word)]] int unknown;
[[gnu::mode(QI)]] int valid;
int later = undeclared;
