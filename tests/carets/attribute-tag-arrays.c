struct Forward;
union Complete { int value; };
enum Bounds { Negative = -2, Positive = 2 };
int runtime;
union Complete aggregate;

#define MINUS_TWO -2
#define MODE(operand) __attribute__((mode(operand)))
int incomplete __attribute__((mode(sizeof(struct Forward[2]) + later1)));
int pointer __attribute__((mode(_Alignof(struct Forward (*)[2]) + later2)));
int missing __attribute__((mode(sizeof(struct Forward[unknown][-3]) + later3)));
int nested __attribute__((mode(sizeof(struct Forward[-2][3]) + later4)));
int unsized __attribute__((mode(sizeof(struct Forward *[]) + later5)));
[[gnu::mode(sizeof(union Complete[MINUS_TWO]) + later6)]] int negative_macro;
[[gnu::mode(sizeof(union Complete[Negative]) + later7)]] int negative_enum;
[[gnu::mode(sizeof(union Complete[1.5]) + later8)]] int non_integer;
[[gnu::mode(sizeof(union Complete[-2][-3]) + later9)]] int negative_dimensions;
[[gnu::mode(sizeof(union Complete[0 && 1 / 0]) + later10)]] int zero;
[[gnu::mode(sizeof(union Complete[Positive]) + later11)]] int fixed;
[[gnu::mode(sizeof(union Complete[runtime]) + later12)]] int variable;
int forwarded MODE(sizeof(const struct Forward[0]) + later13);
[[gnu::mode(sizeof(union Complete[aggregate]) + later14)]] int non_integer_aggregate;
