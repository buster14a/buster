struct Record;
struct Complete { int member; };

#define MODE(operand) __attribute__((mode(operand)))
int introduced MODE(sizeof(struct Fresh *) + y);
int incomplete __attribute__((mode(sizeof(const struct Fresh) + y)));
[[gnu::mode(__alignof__(volatile struct Record) + z)]] int alignment;
int wrong_record __attribute__((mode(sizeof(union Complete *) + y)));
int wrong_enum __attribute__((mode(sizeof(enum Complete *) + y)));
int enum_forward __attribute__((mode(sizeof(enum Forward *) + y)));
int prototype(int parameter [[gnu::mode(sizeof(enum Prototype *) + y)]]);
int macro_query MODE(sizeof(struct Fresh) + z);
int following = missing;
